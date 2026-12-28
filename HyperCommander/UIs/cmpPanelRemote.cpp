#include "stdafx.h"
#include "cmpPanel.hpp"

/// UIs
#include "Components/terminalPage.hpp"
#include "dlgOpts.hpp"
#include "panelPathBar.hpp"
#include "panelSet.hpp"

/// 고유 라이브러리
#include "UniqueLibs/builtInFsModel.hpp"
#include "UniqueLibs/cmnHCUtils.hpp"
#include "UniqueLibs/errorPanelView.hpp"
#include "UniqueLibs/git/core/gitLocation.hpp"
#include "UniqueLibs/plugin/wfxMount.hpp"
#include "UniqueLibs/remote/linkFailure.hpp"
#include "UniqueLibs/remote/panelSessions.hpp"

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/ErrorPanel.h>
#include <fmwidgets/PanelStatusBar.h>
#include <fmwidgets/PanelTabStrip.h>
#include <fmwidgets/StatusBand.h>
#include <fmwidgets/StatusDot.h>

/// 플랫폼/프레임워크 헤더파일
#include <QGraphicsEffect>
#include <QPainter>

// 원격 위치(sftp:// · hc://)를 보이는 탭의 상태 표시. 탭의 점, 위치 줄, 목록 자리의 안내, 상태 줄이
// 모두 remoteState() 하나를 쓴다. 재시도는 중개자가 하고 패널은 결과만 보인다(시안 LinkStates · FlowState).

namespace {
namespace RemotePanel = hc::remote::panel;
using RemotePanel::State;

QJsonObject ConnectionProfiles()
{
    return hc::settings::AppSettings().CommittedObject()["connections"].toObject();
}

RemotePanel::Sessions& Links()
{
    return RemotePanel::Sessions::Shared();
}

QString StateName(State Current)
{
    switch (Current) {
    case State::Ready: return CmpPanel::tr("연결됨");
    case State::Connecting: return CmpPanel::tr("연결 중");
    case State::Waiting: return CmpPanel::tr("응답 필요");
    case State::Retrying: return CmpPanel::tr("다시 연결 중");
    case State::Updating: return CmpPanel::tr("업데이트 중");
    default: return CmpPanel::tr("연결 안 됨");
    }
}

// 목록 위에 테마의 바탕색을 덮어 흐리게 보인다. 불투명도 효과는 목록 뒤의 칠하지 않은 자리가 비쳐 어두워진다.
class FadeEffect final : public QGraphicsEffect {
public:
    explicit FadeEffect(QWidget* Owner)
        : QGraphicsEffect(Owner)
        , owner_(Owner)
    {
    }

protected:
    void draw(QPainter* Painter) override
    {
        // drawSource() 는 자식을 저마다의 QPainter 로 같은 장치에 그려 Painter 의 엔진을 닫는다. 그 뒤에 Painter 로 덧칠하면 죽는다.
        QPoint At;
        const auto Picture = sourcePixmap(Qt::LogicalCoordinates, &At, NoPad);
        Painter->drawPixmap(At, Picture);
        auto Cover = fm::style::themeColorsFor(owner_)[fm::style::Token::Surface];
        Cover.setAlphaF(0.45f);
        Painter->fillRect(QRectF(At, Picture.deviceIndependentSize()), Cover);
    }

private:
    QWidget* owner_;
};
}

State CmpPanel::remoteState(int Index) const
{
    const auto Tab = vecTabStates.value(Index);
    if (!Tab) return State::Ready;
    const auto* Model = static_cast<CFSModel*>(Tab->Model);
    const auto At = Model ? Model->WorkspaceLocation() : Tab->workspace_.location_;
    if (!RemotePanel::IsRemote(At)) return State::Ready;
    const auto Link = Links().Status(RemotePanel::Id(At));
    if (!Model) return State::Offline;
    if (Model->HasPlaceholder()) {
        // 목록이 없는 탭. 연결 자체는 다른 탭이 쓰고 있을 수 있으므로 이 탭이 요청했는지를 함께 본다.
        if (Model->property("hc.remoteError").toString() == "archive.failed") return State::Failed;
        if (Model->property("hc.restorePending").toBool()) return Link == State::Ready || Link == State::Offline ? State::Connecting : Link;
        return Model->property("hc.remoteFailed").toString().isEmpty() || Link == State::Ready ? State::Offline : Link;
    }
    // 받아 둔 목록이 있으면 새 연결 시도도 '다시 연결'이다.
    return Link == State::Connecting ? State::Retrying : Link;
}

void CmpPanel::initializeRemote()
{
    remoteDot_ = new QLabel(ui.frmHDR);
    remoteDot_->setObjectName("hc.panelRemoteState");
    remoteDot_->setFixedWidth(8);
    remoteDot_->hide();
    ui.horizontalLayout->insertWidget(ui.horizontalLayout->indexOf(ui.lblVolumeStatus), remoteDot_);

    remoteBand_ = new fm::ui::StatusBand(this);
    remoteBand_->setObjectName("hc.remoteBand");
    remoteBand_->addAction("connect", tr("지금 연결"));
    // 업데이트는 저절로 끝난다. 그때의 단추만 작게 보인다(시안 PeerUpdating).
    remoteBand_->addAction("retry", tr("지금 다시 연결"), true);
    remoteBand_->addAction("settings", tr("연결 설정 열기"));
    remoteBand_->addAction("stop", tr("그만"));
    remoteBand_->hide();
    ui.verticalLayout->insertWidget(ui.verticalLayout->indexOf(ui.tabWidget), remoteBand_);
    connect(remoteBand_, &fm::ui::StatusBand::actionTriggered, this, &CmpPanel::remoteAction);

    remoteError_ = new fm::ui::ErrorPanel(fm::ui::ErrorPanel::Page, this);
    remoteError_->setObjectName("hc.remoteError");
    remoteError_->setClosable(true);
    remoteError_->addAction("connect", tr("다시 연결"), fm::ui::ErrorPanel::Primary);
    remoteError_->addAction("settings", tr("연결 설정 열기"));
    remoteError_->addAction("stop", tr("그만"));
    remoteError_->addAction("back", tr("이전 위치로"), fm::ui::ErrorPanel::Ghost);
    remoteError_->hide();
    connect(remoteError_, &fm::ui::ErrorPanel::actionTriggered, this, &CmpPanel::remoteAction);
    connect(remoteError_, &fm::ui::ErrorPanel::closeRequested, this, [this] { remoteAction("close"); });

    Links().Observe(this, [this](const QString& Key) { remoteChanged(Key); });
}

void CmpPanel::remoteFailure(CFSModel* Model, const QString& Target, const QString& Code)
{
    Model->setProperty("hc.restorePending", false);
    const auto Where = Model->WorkspaceLocation();
    const bool Here = RemotePanel::IsRemote(Where) && RemotePanel::Id(Where) == Target.section('/', 2, 2);
    if (Code == "cancel" && !Here) {
        // 다른 폴더에 머문 채 직접 취소했으면 아무 안내도 남기지 않는다(시안 FavEdit 표).
        Model->setProperty("hc.remoteFailed", {});
        Model->setProperty("hc.remoteError", {});
        Model->DismissNavigationError();
    } else {
        Model->setProperty("hc.remoteFailed", Target);
        Model->setProperty("hc.remoteError", Code);
        // 요청이 실패했을 뿐이고 중개자는 이미 다시 연결하는 중일 수 있다. 상태를 곧바로 다시 읽는다.
        if (Here && hc::remote::panel::Dropped(Code)) Links().Lost(Target.section('/', 2, 2));
    }
    updateWorkspaceStatus();
    syncPanelChrome();
}

void CmpPanel::remoteChanged(const QString& Key)
{
    const auto Link = Links().Status(Key);
    bool Shown = false;
    for (int Index = 0; Index < vecTabStates.size(); ++Index) {
        if (const auto* Page = Terminal(Index); Page && Page->Key() == Key) Shown = true;
        auto* Model = static_cast<CFSModel*>(vecTabStates[Index]->Model);
        const auto At = Model ? Model->WorkspaceLocation() : vecTabStates[Index]->workspace_.location_;
        const auto Failed = Model ? Model->property("hc.remoteFailed").toString() : QString();
        if (!(RemotePanel::IsRemote(At) && RemotePanel::Id(At) == Key) && Failed.section('/', 2, 2) != Key) continue;
        Shown = true;
        // 끊겼던 연결이 돌아오면 보던 폴더를 새로 읽는다. 뒤에 있는 탭은 앞으로 올 때 읽는다.
        if (Link == State::Ready && Model && !Failed.isEmpty() && !Model->property("hc.restorePending").toBool()
            && RemotePanel::IsRemote(At)) {
            if (Index == ui.tabWidget->currentIndex()) resumeRemote(Index);
            else vecTabStates[Index]->remoteStale_ = true;
        } else if (Model && (Link == State::Retrying || Link == State::Waiting || Link == State::Updating) && !Model->HasPlaceholder()
            && Failed.isEmpty() && RemotePanel::IsRemote(At)) {
            Model->setProperty("hc.remoteFailed", RemotePanel::Path(At));
        }
    }
    if (!Shown) return;
    updateWorkspaceStatus();
    syncPanelChrome();
    processPanelStatusText();
}

void CmpPanel::resumeRemote(int Index)
{
    const auto Tab = vecTabStates.value(Index);
    if (!Tab || !Tab->Model || Index != ui.tabWidget->currentIndex()) return;
    Tab->remoteStale_ = false;
    auto* Model = static_cast<CFSModel*>(Tab->Model);
    const auto Target = Model->property("hc.remoteFailed").toString();
    // 연결 상태를 알리는 중에 이동을 시작하면 같은 목록을 다시 도는 중이다. 다음 차례로 미룬다.
    QTimer::singleShot(0, Model, [this, Model, Target] {
        const auto Current = retrieveFocusState();
        if (!Current || Current->Model != Model || Target.isEmpty()
            || Model->property("hc.remoteFailed").toString() != Target) return;
        ChangeCurrentPath(Target, {});
    });
}

void CmpPanel::activateRemote(int Index)
{
    // 뒤에 있는 동안 연결이 돌아왔으면 이제 보이는 목록을 새로 읽는다.
    if (const auto Tab = vecTabStates.value(Index); Tab && Tab->remoteStale_) resumeRemote(Index);
}

bool CmpPanel::showRemoteStatus()
{
    if (auto* Effect = ui.tabWidget->graphicsEffect(); Effect && Effect->objectName() == "hc.reconnecting")
        Effect->setEnabled(false);
    remoteBand_->hide();
    remoteError_->hide();
    const int Index = ui.tabWidget->currentIndex();
    const auto Tab = vecTabStates.value(Index);
    auto* Model = Tab ? static_cast<CFSModel*>(Tab->Model) : nullptr;
    if (!Model || IsToolTab() || Tab->SystemView || (Tab->QuickView && Tab->QuickView->GetViewMode() == CViewT::VM_DETAIL)) return false;
    const auto Where = Model->WorkspaceLocation();
    const auto Failed = Model->property("hc.remoteFailed").toString();
    const bool Here = RemotePanel::IsRemote(Where);
    if (!Here && Failed.isEmpty()) return false;
    const auto Key = Here ? RemotePanel::Id(Where) : Failed.section('/', 2, 2);
    const auto Pc = hc::remote::panel::Describe(Key, ConnectionProfiles());
    const auto Link = Links().links_.value(Key);
    const auto Code = Model->property("hc.remoteError").toString();
    const auto Jobs = Links().jobs_.value(Key);
    const auto Attempt = [&] {
        return Link.delay_ > 0 ? tr("%1번째 시도 · %2초 뒤").arg(Link.attempt_).arg((Link.delay_ + 999) / 1000)
            : tr("%1번째 시도 중").arg(std::max(1, Link.attempt_));
    };
    const auto Reason = hc::remote::panel::Explain(Code.isEmpty() ? Link.code_ : Code, Pc);
    const auto Show = [&](std::initializer_list<const char*> Ids) {
        for (auto Id : {"connect", "settings", "stop", "back"}) remoteError_->action(Id)->hide();
        for (auto Id : Ids) remoteError_->action(Id)->show();
        remoteError_->setImpact({});
    };

    if (!Here) {
        // 다른 폴더에서 서버로 가려다 실패했다. 지금 폴더에 머물며 이유를 알린다.
        if (Model->property("hc.restorePending").toBool()) return false;
        remoteError_->setSeverity(fm::ui::ErrorPanel::Error);
        remoteError_->setTitle(Reason.title_);
        remoteError_->setDescription(QString(Reason.description_).replace('\n', ' '));
        remoteError_->setDetails(Reason.details_, Reason.details_);
        Show({"connect", "settings"});
        placeError(remoteError_, false);
        return true;
    }
    const auto State = remoteState(Index);
    if (!Model->HasPlaceholder()) {
        if (State == RemotePanel::State::Ready || State == RemotePanel::State::Offline) return false;
        // 받아 둔 목록은 그대로 두고 흐리게 한다.
        if (!ui.tabWidget->graphicsEffect()) {
            auto* Dim = new FadeEffect(ui.tabWidget);
            Dim->setObjectName("hc.reconnecting");
            ui.tabWidget->setGraphicsEffect(Dim);
        }
        ui.tabWidget->graphicsEffect()->setEnabled(true);
        const auto Received = tr("아래 목록은 %1에 받은 내용입니다").arg(Model->property("hc.remoteReceived").toString());
        auto* Connect = remoteBand_->action("connect");
        const bool Stopped = State == RemotePanel::State::Failed;
        Connect->setText(State == RemotePanel::State::Waiting ? tr("비밀번호 입력") : Stopped ? tr("다시 연결") : tr("지금 연결"));
        remoteBand_->action("settings")->setVisible(Stopped && !Pc.peer_);
        remoteBand_->action("stop")->setVisible(!Stopped && State != RemotePanel::State::Updating);
        Connect->setVisible(State != RemotePanel::State::Updating);
        remoteBand_->action("retry")->setVisible(State == RemotePanel::State::Updating);
        remoteBand_->setTone(Stopped ? fm::style::Token::Danger : fm::style::Token::Warn);
        if (State == RemotePanel::State::Updating) {
            remoteBand_->setText(Link.late_ ? tr("%1의 업데이트가 끝나지 않았습니다").arg(Pc.name_)
                    : tr("%1의 HyperCommander를 업데이트하는 중입니다").arg(Pc.name_),
                Link.late_ ? tr("30초마다 다시 연결을 시도합니다.")
                    : tr("끝나면 자동으로 다시 연결합니다. 그동안 추가한 작업은 연결된 뒤 시작합니다."));
        } else if (State == RemotePanel::State::Waiting) {
            remoteBand_->setText(tr("비밀번호를 입력해야 연결할 수 있습니다"), Received);
        } else if (Stopped) {
            remoteBand_->setText(Reason.title_, QString(Reason.description_).section('\n', 0, 0) + " · " + Received);
        } else {
            remoteBand_->setText(Pc.peer_ ? tr("%1에 다시 연결하는 중입니다").arg(Pc.name_)
                : tr("서버가 응답하지 않아 다시 연결하고 있습니다"), Attempt() + " · " + Received);
        }
        remoteBand_->show();
        return true;
    }

    // 보여 줄 목록이 없는 탭: 목록 자리에 이유와 다음 행동을 보인다.
    const bool Known = !Pc.name_.isEmpty();
    remoteError_->setSeverity(fm::ui::ErrorPanel::Info);
    remoteError_->setHint({});
    remoteError_->setDetails({}, {});
    auto* Connect = remoteError_->action("connect");
    Connect->setText(tr("다시 연결"));
    if (!Known) {
        remoteError_->setIcon(fm::ui::ErrorPanel::Unreachable);
        remoteError_->setTitle(tr("등록되지 않은 연결입니다"));
        remoteError_->setDescription(tr("연결 관리에서 삭제했거나 다른 PC에서 만든 위치입니다."));
        Show({"settings"});
    } else if (State == RemotePanel::State::Waiting) {
        remoteError_->setIcon(fm::ui::ErrorPanel::Locked);
        remoteError_->setTitle(tr("비밀번호를 입력해야 연결할 수 있습니다"));
        auto Text = Pc.ask_ ? tr("%1의 비밀번호는 저장하지 않도록 설정되어 있습니다.").arg(Pc.name_)
            : tr("%1에 저장한 비밀번호가 없습니다.").arg(Pc.name_);
        if (Jobs) Text += '\n' + tr("기다리는 파일 작업이 %1개 있습니다. 연결되면 이어서 진행합니다.").arg(Jobs);
        remoteError_->setDescription(Text);
        Connect->setText(tr("비밀번호 입력"));
        Show({"connect"});
    } else if (State == RemotePanel::State::Failed) {
        remoteError_->setIcon(fm::ui::ErrorPanel::Unreachable);
        remoteError_->setTitle(Reason.title_);
        remoteError_->setDescription(Reason.description_);
        remoteError_->setDetails({}, Reason.details_);
        if (Code == "archive.failed") Connect->setText(tr("다시 시도"));
        if (Reason.settings_) Show({"connect", "settings"});
        else Show({"connect"});
    } else if (State == RemotePanel::State::Offline) {
        remoteError_->setIcon(fm::ui::ErrorPanel::Reconnect);
        remoteError_->setTitle(tr("%1에 연결되어 있지 않습니다").arg(Pc.name_));
        remoteError_->setDescription(tr("연결하면 이 폴더를 엽니다."));
        Connect->setText(tr("연결"));
        if (Pc.peer_) Show({"connect"});
        else Show({"connect", "settings"});
    } else {
        remoteError_->setIcon(fm::ui::ErrorPanel::Reconnect);
        remoteError_->setTitle(State == RemotePanel::State::Updating
            ? tr("%1의 HyperCommander를 업데이트하는 중입니다").arg(Pc.name_)
            : Link.state_ == RemotePanel::State::Ready ? tr("압축 파일을 여는 중입니다") : tr("%1에 연결하는 중입니다").arg(Pc.name_));
        remoteError_->setDescription(State == RemotePanel::State::Retrying ? Attempt() : Pc.address_);
        Show({"stop"});
    }
    // 이전 위치는 실제로 돌아갈 곳이 있을 때만 보인다. 연결 중에는 '그만'이 그 자리를 맡는다.
    auto* Back = remoteError_->action("back");
    Back->setRole(State == RemotePanel::State::Waiting ? fm::ui::Button::Normal : fm::ui::Button::Subtle);
    if (State != RemotePanel::State::Connecting && State != RemotePanel::State::Retrying && State != RemotePanel::State::Updating)
        Back->setVisible(CanNavigateHistory(-1));
    placeError(remoteError_, true);
    return true;
}

void CmpPanel::remoteAction(const QString& Id)
{
    if (Id == "settings") {
        QMainOpts Options(this);
        Options.ShowSearchPage("connections");
        Options.exec();
        return;
    }
    const auto Tab = retrieveFocusState();
    auto* Model = Tab ? static_cast<CFSModel*>(Tab->Model) : nullptr;
    if (!Model) return;
    emit sig_NotifyPanelActivated();
    const auto Where = Model->WorkspaceLocation();
    const bool Here = RemotePanel::IsRemote(Where);
    const auto Failed = Model->property("hc.remoteFailed").toString();
    const auto Target = !Failed.isEmpty() ? Failed : Here ? RemotePanel::Path(Where) : QString();
    if (Id == "connect" || Id == "retry") {
        // 비밀번호 창이 이미 열려 있으면 그 창을 앞으로 가져온다.
        for (auto* Dialog : window()->findChildren<QDialog*>())
            if (Dialog->isVisible() && Dialog->objectName().startsWith("auth.")) {
                Dialog->raise();
                Dialog->activateWindow();
                return;
            }
        if (!Target.isEmpty()) ChangeCurrentPath(Target, {});
    } else if (Id == "back") {
        Model->setProperty("hc.remoteFailed", {});
        NavigateHistory(-1);
    } else {
        // 그만 · 닫기: 받아 둔 목록이나 지금 폴더에 머문다.
        Model->setProperty("hc.restoreTicket", {});
        Model->setProperty("hc.restorePending", false);
        if (Id == "stop" && !Target.isEmpty()) {
            Model->setProperty("hc.remoteError", "stopped");
            Links().Stop(Target.section('/', 2, 2));
        }
        if (!Here) {
            Model->setProperty("hc.remoteFailed", {});
            Model->setProperty("hc.remoteError", {});
            Model->DismissNavigationError();
        }
        updateWorkspaceStatus();
        syncPanelChrome();
    }
    SetFocusView(CurrentTabIndex());
}

void CmpPanel::disconnectRemote(const QString& Key)
{
    Links().Close(Key);
    for (auto* Panel : CPanelSet::All(this)) {
        for (const auto& Tab : std::as_const(Panel->vecTabStates)) {
            auto* Model = static_cast<CFSModel*>(Tab->Model);
            if (!Model) continue;
            const auto Where = Model->WorkspaceLocation();
            if (!RemotePanel::IsRemote(Where) || RemotePanel::Id(Where) != Key) continue;
            for (auto Name : {"hc.restoreTicket", "hc.remoteFailed", "hc.remoteError", "hc.remoteCapacity"}) Model->setProperty(Name, {});
            Model->setProperty("hc.restorePending", false);
            if (Model->IsLoading()) Model->CancelNavigation(true);
            Model->SetPlaceholder(Where, tr("연결 안 됨"));
            emit Model->sigChangedDirectory(RemotePanel::Path(Where));
        }
        Panel->updateWorkspaceStatus();
        Panel->syncPanelChrome();
        Panel->processPanelStatusText();
    }
}

static QString ReadablePlace(const QString& Path)
{
    if (!RemotePanel::IsRemote(Path)) return QDir::toNativeSeparators(hc::wfx::Shown(Path));
    const auto At = RemotePanel::ParsePath(Path);
    return At ? RemotePanel::Label(*At, ConnectionProfiles(), true) : RemotePanel::Readable(Path);
}

QString CmpPanel::PlaceText() const
{
    const auto* Page = Terminal();
    const auto Path = Page ? RemotePanel::Path(Page->Folder()) : CurrentPath();
    if (!Page && CurrentTabIndex() >= 0 && ui.tabWidget->currentWidget() &&
        ui.tabWidget->currentWidget()->objectName() == "hc.git.page") return ui.tabWidget->tabText(CurrentTabIndex());
    if (!Page && Path.startsWith("git://") && CurrentTabIndex() >= 0) return ui.tabWidget->tabText(CurrentTabIndex());
    return ReadablePlace(Path);
}

CFSModel* CmpPanel::TargetModel() const
{
    const auto* Grid = qobject_cast<CGridView*>(GetFocusView(CurrentTabIndex()));
    auto* Model = Grid ? qobject_cast<CFSModel*>(Grid->BaseModel()) : nullptr;
    // 도구 화면이나 미리 보기가 덮은 패널에서는 마지막에 쓴 폴더 탭이다. 패널이 둘일 때는 전부터 원본 폴더를 처음 값으로 보였다.
    if (const auto* Set = CPanelSet::Owner(this); !Model && Set && Set->Count() > 2) Model = FolderModel();
    return Model && Model->GetRoot() && !Model->IsSearchResults() ? Model : nullptr;
}

QString CmpPanel::TargetText() const
{
    const auto* Model = TargetModel();
    if (!Model) return {};
    const auto Location = Model->WorkspaceLocation();
    const int Tab = FindTab(Model->property("hc.tabId").toString());
    if (hc::git::IsGit(Location) && Tab >= 0) return ui.tabWidget->tabText(Tab);
    // 압축 파일 안의 경로는 그 파일부터 센다. 어느 압축 파일인지 함께 적는다.
    if (Location.kind_ == hc::storage::LocatorKind::Archive) {
        hc::workspace::TabState Place;
        Place.location_ = Location;
        return PlaceText(Place);
    }
    return ReadablePlace(RemotePanel::IsRemote(Location) ? RemotePanel::Path(Location) : Model->GetCurrentPathWithRoot());
}

QString CmpPanel::TitleText() const
{
    const int Index = CurrentTabIndex();
    // 붙인 이름은 터미널과 원격 폴더에서도 탭의 이름이다.
    if (const auto State = vecTabStates.value(Index); State && !State->workspace_.name_.isEmpty()) return State->workspace_.name_;
    const auto Name = Index >= 0 ? tabCaption(Index) : QString();
    if (!Name.isEmpty() && !Terminal() && (SystemView(Index) || RegistryView(Index) || EnvironmentView(Index) || !RemotePanel::IsRemote(CurrentPath()))) return Name;
    return PlaceText();
}

void CmpPanel::syncRemoteTab(int Index)
{
    auto* Bar = tabs_->tabBar();
    auto* Marker = Bar->tabButton(Index, QTabBar::RightSide);
    const bool Ours = Marker && Marker->objectName() == "hc.remoteStatus";
    // 터미널 탭은 연결이 아니라 셸의 상태를 알린다. 끊긴 셸은 다시 연결되어도 살아나지 않는다.
    const auto* Page = Terminal(Index);
    const auto Shell = Page ? Page->CurrentState() : CTerminalPage::State::Open;
    const auto State = !Page ? remoteState(Index)
        : Shell == CTerminalPage::State::Lost || Shell == CTerminalPage::State::Failed ? RemotePanel::State::Failed
        : Shell == CTerminalPage::State::Ended ? RemotePanel::State::Offline : RemotePanel::State::Ready;
    // 연결된 탭에는 점을 두지 않는다. 위치 줄의 점과 용량이 그 상태를 알린다(시안 Remote · Terminal · PeerUpdating).
    if (State == RemotePanel::State::Ready || State == RemotePanel::State::Updating || (Marker && !Ours)) {
        if (Ours) {
            Bar->setTabButton(Index, QTabBar::RightSide, nullptr);
            Marker->deleteLater();
        }
        return;
    }
    auto* Dot = qobject_cast<QLabel*>(Marker);
    if (!Dot) {
        Dot = new QLabel(Bar);
        Dot->setObjectName("hc.remoteStatus");
        Dot->setFixedSize(12, 16);
        Dot->setAlignment(Qt::AlignCenter);
        Dot->setAttribute(Qt::WA_TransparentForMouseEvents);
        Bar->setTabButton(Index, QTabBar::RightSide, Dot);
    }
    Dot->setPixmap(RemotePanel::StatusIcon(Bar, State).pixmap(QSize(16, 16), Bar->devicePixelRatioF()));
    Dot->setAccessibleName(Page ? Page->Header() : StateName(State));
}

void CmpPanel::syncRemoteHeader()
{
    const int Index = ui.tabWidget->currentIndex();
    const auto Tab = vecTabStates.value(Index);
    const auto* Model = Tab && !Tab->SystemView && !Tab->tool_ ? static_cast<CFSModel*>(Tab->Model) : nullptr;
    const bool Remote = Model && RemotePanel::IsRemote(Model->WorkspaceLocation());
    const auto State = Remote ? remoteState(Index) : RemotePanel::State::Offline;
    const bool Dot = State == RemotePanel::State::Ready || State == RemotePanel::State::Updating;
    remoteDot_->setVisible(Dot && Remote);
    if (!Remote) return;
    if (Dot) {
        remoteDot_->setPixmap(fm::ui::statusDot(remoteDot_, State == RemotePanel::State::Ready ? fm::style::Token::Ok : fm::style::Token::Warn));
        remoteDot_->setAccessibleName(StateName(State));
    }
    setRemoteVolume(State == RemotePanel::State::Ready ? Model->property("hc.remoteCapacity").toString() : StateName(State));
}

bool CmpPanel::remoteStatusText()
{
    const int Index = ui.tabWidget->currentIndex();
    const auto Tab = vecTabStates.value(Index);
    const auto* Model = Tab ? static_cast<CFSModel*>(Tab->Model) : nullptr;
    if (!status_ || !Model || !RemotePanel::IsRemote(Model->WorkspaceLocation())) return false;
    const auto State = remoteState(Index);
    if (State == RemotePanel::State::Ready) return false;
    const auto Key = RemotePanel::Id(Model->WorkspaceLocation());
    const auto Link = Links().links_.value(Key);
    if (Model->HasPlaceholder()) {
        const bool Stopped = State == RemotePanel::State::Failed;
        status_->setLeftText(Stopped ? tr("%1번 시도 · %2에 멈춤").arg(std::max(1, Link.attempt_)).arg(Link.stopped_.toString("HH:mm:ss"))
            : StateName(State));
        status_->setRightText(Stopped ? QString() : hc::remote::panel::Describe(Key, ConnectionProfiles()).address_);
    } else {
        const auto First = Model->rowCount() ? Model->GetFileInfo(Model->index(0, 0)) : nullptr;
        const int Parent = First && First->Name_ == ".." ? 1 : 0;
        status_->setLeftText(tr("파일 %1개 · 폴더 %2개").arg(Model->GetFileCount()).arg(std::max(0, Model->GetDirectoryCount() - Parent)));
        const auto Jobs = Links().jobs_.value(Key);
        // 업데이트하는 동안에는 언제 읽은 목록인지 보인다. 다시 연결하는 중이면 위의 띠가 그 시각을 알린다.
        if (State == RemotePanel::State::Updating) {
            const auto Style = static_cast<TyEnSizeStyle>(hc::settings::AppSettings().SizeStyle(false));
            status_->setLeftText(tr("파일 %1 / %2개 선택 · %3 / %4").arg(Tab->SelectedFileCount).arg(Tab->footerFileCount_)
                .arg(GetFormattedSizeText(Tab->SelectedSize, Style), GetFormattedSizeText(Tab->footerTotalSize_, Style)));
            status_->setRightText(tr("폴더 %1개 · 마지막으로 읽은 목록 %2").arg(std::max(0, Model->GetDirectoryCount() - Parent))
                .arg(Model->property("hc.remoteReceivedAt").toString()));
        } else status_->setRightText(Jobs ? tr("전송 %1개 대기 중").arg(Jobs) : QString());
    }
    status_->setToolTip({});
    return true;
}
