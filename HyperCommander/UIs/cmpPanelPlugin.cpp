#include "stdafx.h"
#include "cmpPanel.hpp"

/// UIs
#include "panelPathBar.hpp"
#include "panelSet.hpp"

/// 고유 라이브러리
#include "UniqueLibs/builtInFsModel.hpp"
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/commandUiConfig.hpp"
#include "UniqueLibs/fileJobUi.hpp"
#include "UniqueLibs/plugin/wfxMount.hpp"
#include "UniqueLibs/qtDialogFrame.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/remote/panelLocation.hpp"

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/CommandLine.h>
#include <fmwidgets/Glyph.h>
#include <fmwidgets/LabelTone.h>
#include <fmwidgets/BreadcrumbBar.h>
#include <fmwidgets/DriveButton.h>
#include <fmwidgets/SegmentedControl.h>
#include <fmwidgets/StatusDot.h>

/// 플랫폼/프레임워크 헤더파일
#include <QHeaderView>
#include <QMainWindow>
#include <QStatusBar>
#include <QTreeWidget>

// 파일 시스템 플러그인(WFX) 위치를 보이는 탭의 머리 줄과 동작(시안 WfxPanel · WfxAsk).
// 플러그인을 부르는 일은 모두 hc::wfx::Later로 작업 스레드에서 한다. 멈춘 플러그인이 화면을 멈추지 않는다.

namespace {
namespace Wfx = hc::wfx;
using hc::storage::OperationContext;
using hc::storage::Result;

// 끊는 중인 연결: 연결 열쇠 + 첫 폴더 이름. 두 패널이 함께 본다.
QSet<QString>& Leaving()
{
    static QSet<QString> Items;
    return Items;
}

QString LeavingKey(const Wfx::Mount& At, const QString& Path) { return At.Key() + '\\' + Wfx::Connection(Path).toCaseFolded(); }

OperationContext Limit(int Seconds)
{
    OperationContext Context;
    Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(Seconds);
    return Context;
}

struct Question
{
    QString caption_, subtitle_, quote_, text_, hint_, yes_, no_;
    const char* name_ = "";
    fm::ui::glyph::Glyph glyph_ = fm::ui::glyph::Server;
};

// 플러그인이 끼어드는 확인 창(시안 WfxAsk). 플러그인이 준 글자는 띠 안에 일반 글자로만 보인다.
int AskPlugin(QWidget* Parent, const Question& Ask)
{
    QDialog Dialog(Parent->window());
    Dialog.setObjectName(Ask.name_);
    Dialog.setWindowTitle(Ask.caption_);
    auto* Rows = new QVBoxLayout(&Dialog);
    const auto Metrics = hc::ui::FrameMetrics(&Dialog);
    Rows->setSpacing(Metrics.bodySpacing_);
    const auto Add = [&](const QString& Text) {
        auto* Label = new QLabel(&Dialog);
        Label->setTextFormat(Qt::PlainText);
        Label->setText(Text);
        Label->setWordWrap(true);
        Rows->addWidget(Label);
        return Label;
    };
    if (!Ask.text_.isEmpty()) Add(Ask.text_);
    if (!Ask.quote_.isEmpty()) {
        auto* Quote = fm::ui::labelTone(Add(Ask.quote_), fm::style::Token::Fg2, true);
        Quote->setObjectName("hc.wfx.quote");
        auto Colors = Quote->palette();
        Colors.setColor(QPalette::Window, fm::style::themeColorsFor(&Dialog)[fm::style::Token::Alt]);
        Quote->setPalette(Colors);
        Quote->setAutoFillBackground(true);
        Quote->setContentsMargins(Metrics.bodySpacing_, Metrics.bodySpacing_ / 2, Metrics.bodySpacing_, Metrics.bodySpacing_ / 2);
    }
    if (!Ask.hint_.isEmpty()) fm::ui::labelTone(Add(Ask.hint_), fm::style::Token::Fg3, true);
    Rows->addStretch();
    auto* Footer = hc::ui::ApplyDialogFrame(&Dialog, {Ask.caption_, Ask.subtitle_, Ask.glyph_, true, true, false});
    auto* No = new QPushButton(Ask.no_, &Dialog);
    auto* Yes = new QPushButton(Ask.yes_, &Dialog);
    No->setObjectName("hc.wfx.no");
    Yes->setObjectName("hc.wfx.yes");
    hc::ui::MoveToFooter(Footer, No);
    hc::ui::MoveToFooter(Footer, Yes, true);
    Yes->setDefault(true);
    QObject::connect(Yes, &QPushButton::clicked, &Dialog, &QDialog::accept);
    // 창을 닫은 것과 '아니요'는 다르다. 닫으면 다음에 다시 묻는다.
    QObject::connect(No, &QPushButton::clicked, &Dialog, [&Dialog] { Dialog.done(2); });
    Dialog.resize(640, std::max(252, Dialog.sizeHint().height()));
    return Dialog.exec();
}

QString EventName(int Type)
{
    switch (Type) {
    case 1: return CmpPanel::tr("연결");
    case 2: return CmpPanel::tr("연결 끊음");
    case 3: return CmpPanel::tr("안내");
    case 4: return CmpPanel::tr("전송 완료");
    case 5: return CmpPanel::tr("연결 완료");
    case 6: return CmpPanel::tr("오류");
    default: return CmpPanel::tr("작업 완료");
    }
}

// 플러그인 레코드의 배경 전송 답. 아직 묻지 않았으면 비어 있다.
std::optional<bool> BackgroundAnswer(const QString& Binary)
{
    for (const auto& Value : hc::settings::AppSettings().Plugins("wfx")) {
        const auto Record = Value.toObject();
        if (QDir::cleanPath(Record["path"].toString()).compare(QDir::cleanPath(Binary), Qt::CaseInsensitive) == 0
            && Record["backgroundTransfer"].isBool()) return Record["backgroundTransfer"].toBool();
    }
    return {};
}

void RememberBackground(const QString& Binary, bool Allowed)
{
    auto Items = hc::settings::AppSettings().Plugins("wfx");
    for (qsizetype Index = 0; Index < Items.size(); ++Index) {
        auto Record = Items[Index].toObject();
        if (QDir::cleanPath(Record["path"].toString()).compare(QDir::cleanPath(Binary), Qt::CaseInsensitive)) continue;
        Record["backgroundTransfer"] = Allowed;
        Items[Index] = Record;
        hc::settings::AppSettings().SetPlugins("wfx", Items);
        return;
    }
}

// 이 연결을 쓰는 끝나지 않은 파일 작업.
std::vector<std::string> JobsIn(const Wfx::Mount& At, const QString& Name)
{
    std::vector<std::string> Ids;
    const auto Bridge = TyStCommandMgr::GetInstance()->Bridge();
    if (!Bridge || !Bridge->FileJobs()) return Ids;
    const auto Here = [&](const std::string& Value) {
        // 작업 기록에는 위치가 보통 글자로 남는다(wfx:<연결>:\…).
        const auto Place = hc::storage::ParseLocator(Value);
        const auto Root = QString::fromStdString(Place.HasValue() ? Place.Value().root_ : Value);
        return Root.startsWith("wfx:") && Root.section(':', 1, 1) == At.Key() && Wfx::Connection(Wfx::RemotePath(Root)).compare(Name, Qt::CaseInsensitive) == 0;
    };
    using hc::operations::JobState;
    for (const auto& Job : Bridge->FileJobs()->Scheduler().Snapshots())
        if (Job.state_ != JobState::Completed && Job.state_ != JobState::Failed && Job.state_ != JobState::Cancelled
            && (Here(Job.metadata_.source_) || Here(Job.metadata_.destination_))) Ids.push_back(Job.id_);
    return Ids;
}

// QMessageBox는 글자를 보고 HTML인지 스스로 정한다. 플러그인이 준 이름이 들어가므로 일반 글자로 못 박는다.
void Warn(QWidget* Parent, const QString& Title, const QString& Text)
{
    hc::ui::MessageDialog Box(QMessageBox::Warning, Title, Text, QMessageBox::Ok, Parent);
    Box.setTextFormat(Qt::PlainText);
    Box.TranslateStandardButtons();
    Box.exec();
}

bool OpenWithShell(const QString& Path)
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const auto Native = Path.toStdWString();
    SHELLEXECUTEINFOW Info{sizeof(Info)};
    Info.nShow = SW_NORMAL;
    Info.lpVerb = L"open";
    Info.lpFile = Native.c_str();
    const bool Started = ShellExecuteExW(&Info);
    CoUninitialize();
    return Started;
}
}

void CmpPanel::initializePlugin()
{
    pluginDot_ = new QLabel(ui.frmHDR);
    pluginDot_->setObjectName("hc.panelPluginState");
    pluginDot_->setFixedWidth(8);
    pluginDot_->hide();
    ui.horizontalLayout->insertWidget(ui.horizontalLayout->indexOf(ui.lblVolumeStatus), pluginDot_);
    // 빈 자리는 늘어나는 글자 칸이 갖는다. 간격이 40 px을 따로 차지하면 연결 이름이 잘린다.
    ui.horizontalSpacer->changeSize(0, 20, QSizePolicy::Expanding, QSizePolicy::Minimum);
    ui.horizontalLayout->invalidate();
    const auto Add = [this](const QString& Text, const char* Name) {
        auto* Button = new fm::ui::Button(Text, ui.frmHDR);
        Button->setObjectName(Name);
        Button->setCompact(true);
        Button->setFocusPolicy(Qt::TabFocus);
        Button->hide();
        ui.horizontalLayout->insertWidget(ui.horizontalLayout->indexOf(viewMode_), Button);
        return Button;
    };
    pluginEvents_ = Add(tr("연결 기록"), "hc.panelPluginEvents");
    connect(pluginEvents_, &QPushButton::clicked, this, [this] { emit sig_NotifyPanelActivated(); showPluginEvents(); });
    pluginDisconnect_ = Add(tr("연결 끊기"), "hc.panelPluginDisconnect");
    connect(pluginDisconnect_, &QPushButton::clicked, this, [this] { emit sig_NotifyPanelActivated(); disconnectPlugin(); });
    connect(&Wfx::Mounts::Shared(), &Wfx::Mounts::Changed, this, &CmpPanel::pluginChanged);
    connect(&Wfx::Mounts::Shared(), &Wfx::Mounts::Modified, this, [this](const QString& Key) {
        const auto Tab = retrieveFocusState();
        auto* Model = Tab ? static_cast<CFSModel*>(Tab->Model) : nullptr;
        const auto At = Model ? Wfx::Mounts::Shared().Find(Model->WorkspaceLocation()) : nullptr;
        if (At && At->Key() == Key && !Model->IsLoading()) Model->Refresh();
    });
}

std::shared_ptr<hc::wfx::Mount> CmpPanel::pluginMount(QString* Path) const
{
    const auto Tab = vecTabStates.value(ui.tabWidget->currentIndex());
    if (!Tab || Tab->tool_ || Tab->SystemView) return {};
    const auto* Model = static_cast<const CFSModel*>(Tab->Model);
    if (!Model) return {};
    const auto Where = Model->WorkspaceLocation();
    if (Path) *Path = Wfx::IsWfx(Where) ? Wfx::RemotePath(QString::fromStdString(Where.root_)) : QString();
    return Wfx::Mounts::Shared().Find(Where);
}

void CmpPanel::pluginMessage(const QString& Text)
{
    if (auto* Main = qobject_cast<QMainWindow*>(window())) Main->statusBar()->showMessage(Text, 10000);
}

void CmpPanel::pluginChanged(const QString& Key)
{
    // 저장한 답은 보이지 않는 탭의 연결에도 적용한다.
    if (const auto Open = Wfx::Mounts::Shared().Find("wfx:" + Key + ':'); Open && Open->AsksBackground())
        if (const auto Answer = BackgroundAnswer(Open->Binary())) Open->SetBackgroundConsent(*Answer);
    const auto At = pluginMount();
    if (!At || At->Key() != Key) return;
    syncPanelChrome();
    processPanelStatusText();
    if (const auto Tab = retrieveFocusState()) if (auto* Grid = qobject_cast<CGridView*>(Tab->View)) Grid->RequestAutomaticColumns();
    emit sigTerminalChanged();
}

void CmpPanel::askPluginBackground(const hc::wfx::Mount& At)
{
    const QPointer<CmpPanel> Guard(this);
    const int Answer = AskPlugin(this, {tr("%1 플러그인의 배경 전송").arg(At.Name()), tr("%1 플러그인").arg(At.Name()), {},
        tr("이 플러그인은 파일을 보내고 받을 때 따로 연결할 수 있습니다. 허용하면 전송하는 동안에도 폴더를 계속 볼 수 있습니다."),
        tr("답을 기억합니다. 설정의 플러그인 관리에서 바꿀 수 있습니다."), tr("허용(&Y)"), tr("허용 안 함(&N)"), "hc.wfx.background"});
    if (Answer == QDialog::Rejected) return;
    RememberBackground(At.Binary(), Answer == QDialog::Accepted);
    for (const auto& Open : Wfx::Mounts::Shared().OfBinary(At.Binary())) Open->SetBackgroundConsent(Answer == QDialog::Accepted);
}

// 설정에서 답을 바꾸면 열린 연결에도 바로 적용한다.
void CmpPanel::ApplyPluginConsent()
{
    for (const auto& Open : Wfx::Mounts::Shared().OfBinary())
        if (Open->AsksBackground()) Open->SetBackgroundConsent(BackgroundAnswer(Open->Binary()).value_or(false));
}

// 다른 보기로 바뀌는 갈래에서도 단추가 남지 않도록 머리 줄을 그리기 전에 부른다.
void CmpPanel::syncPluginHeader()
{
    QString Path;
    const auto At = pluginMount(&Path);
    // 첫 폴더가 연결 하나다. 끊는 함수가 없으면 연결이라는 개념이 없는 플러그인이다.
    const bool Inside = At && At->Has("FsDisconnect") && !Wfx::Connection(Path).isEmpty();
    const bool Closing = Inside && Leaving().contains(LeavingKey(*At, Path));
    // 배경 전송은 이 연결을 처음 볼 때 한 번 묻는다. 두 패널이 함께 보고 있어도 창은 하나다.
    static QSet<QString> Asked;
    if (At && At->Info()->ready_ && At->AsksBackground() && !Asked.contains(At->Binary()) && !BackgroundAnswer(At->Binary())) {
        Asked.insert(At->Binary());
        QTimer::singleShot(0, this, [this, At] { askPluginBackground(*At); });
    }
    pluginDot_->setVisible(Inside);
    pluginEvents_->setVisible(Inside);
    pluginDisconnect_->setVisible(Inside);
    pluginDisconnect_->setEnabled(!Closing);
    if (!Inside) return;
    // 머리 줄의 다른 단추 · 보기 묶음과 같은 크기(시안 xs 24 · 12 px). 종이색이 아닌 디자인은 단추의 기본 글자다.
    const auto Font = fm::style::themeColorsFor(this).isPaperFluent() ? fm::style::pixelFont(font(), 12) : font();
    for (auto* Button : {pluginEvents_, pluginDisconnect_}) if (Button->font() != Font) Button->setFont(Font);
    pluginDot_->setPixmap(fm::ui::statusDot(pluginDot_, Closing ? fm::style::Token::Warn : fm::style::Token::Ok));
    pluginDot_->setAccessibleName(Closing ? tr("연결을 끊는 중") : tr("연결됨"));
}

// 위치 단추 · 경로 · 연결 이름. 플러그인 위치가 아니면 아무것도 바꾸지 않는다.
void CmpPanel::syncPluginLocation()
{
    QString Path;
    const auto At = pluginMount(&Path);
    if (!At) return;
    drive_->setProperty("fm.remote", true);
    drive_->setText(Wfx::PlainText(At->Name(), 40));
    path_->SetBreadcrumbsEnabled(true);
    ui.lblVolumeStatus->setTextFormat(Qt::PlainText);
    ui.lblVolumeStatus->setText(!pluginDot_->isVisibleTo(ui.frmHDR) ? QString()
        : Leaving().contains(LeavingKey(*At, Path)) ? tr("연결을 끊는 중") : Wfx::PlainText(Wfx::Connection(Path)));
    ui.lblVolumeStatus->setToolTip(Wfx::ToolTip(ui.lblVolumeStatus->text()));
}

// 탭 이름은 '&'를 단축키로 읽는다. 플러그인이 준 폴더 이름은 글자 그대로 보인다.
bool CmpPanel::setPluginTabText(int Index, const QString& Path)
{
    const auto At = Wfx::Mounts::Shared().Find(Path);
    if (!At) return false;
    const auto Leaf = Wfx::RemotePath(Path).section('\\', -1);
    ui.tabWidget->setTabText(Index, Wfx::PlainLabel(Leaf.isEmpty() ? At->Name() : Leaf));
    ui.tabWidget->setTabToolTip(Index, Wfx::ToolTip(Wfx::DisplayPath(Path)));
    return true;
}

bool CmpPanel::openPluginEntry(CFSModel* Model, const QModelIndex& Index)
{
    const auto Entry = Model->GetFileInfo(Index);
    if (!Entry || !Entry->storageEntry_ || !Wfx::IsWfx(Entry->storageEntry_->locator_)) return false;
    const auto Place = QString::fromStdString(Entry->storageEntry_->locator_.root_);
    const auto At = Wfx::Mounts::Shared().Find(Place);
    const QPersistentModelIndex Row(Index);
    const QPointer<CFSModel> Guard(Model);
    // HC가 연다. 서버의 파일은 보기로 연다. 내려받아 실행하는 일은 하지 않는다.
    const auto Here = [this, Guard, Row, At, Place] {
        if (At && At->Info()->local_) { openPluginLocal(At, Wfx::RemotePath(Place)); return; }
        if (Guard && Row.isValid())
            if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge()) Bridge->ExecuteCommand("hc.viewer.open", Row);
    };
    if (!At || !At->Has("FsExecuteFile")) { Here(); return true; }
    if (Model->property("hc.pluginOpening").toBool()) return true;
    Model->setProperty("hc.pluginOpening", true);
    const auto Name = Wfx::PlainText(Entry->Name_);
    pluginMessage(tr("%1 플러그인에서 여는 중 · %2").arg(At->Name(), Name));
    Wfx::Later(this, [At, Place] { return At->Execute(Wfx::RemotePath(Place), "open", Limit(120)); },
        [this, Guard, At, Here, Name](const Result<Wfx::Opened>& Reply) {
            if (Guard) Guard->setProperty("hc.pluginOpening", {});
            pluginMessage({});
            if (!Reply.HasValue()) {
                const auto& Failure = Reply.Failure();
                // 창을 띄울 권한을 주지 않은 플러그인에도 파일은 열 수 있어야 한다.
                if (Failure.category_ == hc::storage::ErrorCategory::Unsupported || Failure.code_ == "host-wfx-ui-denied") { Here(); return; }
                Warn(window(), tr("%1 플러그인").arg(At->Name()), tr("%1을(를) 열지 못했습니다.").arg(Name) + '\n' + Wfx::Explain(Failure));
                return;
            }
            if (Reply.Value().code_ == -1) Here();
            else if (Reply.Value().code_ == -2) followPluginTarget(Guard, At, Reply.Value().target_, Name);
        });
    return true;
}

void CmpPanel::openPluginLocal(const std::shared_ptr<hc::wfx::Mount>& At, const QString& Path)
{
    Wfx::Later(this, [At, Path] { return At->LocalPath(Path, Limit(30)); }, [this, At](const Result<QString>& Local) {
        if (!Local.HasValue())
            Warn(window(), tr("%1 플러그인").arg(At->Name()), tr("원래 파일을 찾지 못했습니다.") + '\n' + Wfx::Explain(Local.Failure()));
        else if (Local.Value().endsWith(".reg", Qt::CaseInsensitive)) pluginMessage(tr("레지스트리 파일은 원래 폴더에서 여세요: %1").arg(Local.Value()));
        else if (!OpenWithShell(Local.Value())) pluginMessage(tr("파일을 열지 못했습니다: %1").arg(Local.Value()));
    });
}

void CmpPanel::followPluginTarget(CFSModel* Model, const std::shared_ptr<hc::wfx::Mount>& At, const QString& Target, const QString& Name)
{
    const auto Place = Wfx::Target(*At, Target);
    if (Place.isEmpty()) {
        Warn(window(), tr("%1 플러그인").arg(At->Name()), tr("플러그인이 알려 준 위치가 올바르지 않습니다."));
        return;
    }
    const QPointer<CFSModel> Guard(Model);
    const auto Shown = Wfx::DisplayPath(Place);
    const bool Inside = !Shown.isEmpty();
    if (AskPlugin(this, {tr("링크가 가리키는 위치로 이동할까요?"), Name + " · " + tr("%1 플러그인").arg(At->Name()), Inside ? Shown : Place, {},
            Inside ? tr("위 위치는 플러그인이 알려 준 서버의 폴더입니다.") : Place.startsWith("\\\\") ? tr("위 위치는 이 플러그인 밖의 네트워크 폴더입니다. 파일을 실행하지 않습니다.")
                : tr("위 위치는 이 PC의 폴더입니다. 파일을 실행하지 않습니다."),
            tr("이동(&O)"), tr("취소(&C)"), "hc.wfx.link", fm::ui::glyph::Folder}) != QDialog::Accepted) return;
    const auto Tab = retrieveFocusState();
    // 묻는 동안 다른 탭으로 옮겼으면 엉뚱한 탭이 움직인다.
    if (!Guard || !Tab || Tab->Model != Guard) return;
    ChangeCurrentPath(Place, {});
}

void CmpPanel::disconnectPlugin()
{
    QString Path;
    const auto At = pluginMount(&Path);
    const auto Name = Wfx::Connection(Path);
    if (!At || Name.isEmpty()) return;
    const auto Key = LeavingKey(*At, Path);
    if (Leaving().contains(Key)) return;
    if (const auto Busy = JobsIn(*At, Name); !Busy.empty()) {
        if (AskPlugin(this, {tr("연결을 끊고 작업을 취소할까요?"), Wfx::PlainText(Name) + " · " + tr("%1 플러그인").arg(At->Name()), {},
                tr("이 연결에서 파일 작업 %1개를 하고 있습니다. 연결을 끊으면 이 작업을 취소합니다. 이미 옮긴 파일은 그대로 둡니다.").arg(Busy.size()), {},
                tr("연결 끊기(&D)"), tr("취소(&C)"), "hc.wfx.disconnect"}) != QDialog::Accepted) return;
        // 묻는 동안 끝난 작업이 있을 수 있어 다시 찾는다.
        if (const auto Bridge = TyStCommandMgr::GetInstance()->Bridge(); Bridge && Bridge->FileJobs())
            for (const auto& Id : JobsIn(*At, Name)) (void)Bridge->FileJobs()->Scheduler().Cancel(Id);
    }
    Leaving().insert(Key);
    // 다른 워크스페이스의 탭도 이 연결을 쓸 수 있다.
    for (auto* Panel : CPanelSet::All(this)) Panel->syncPanelChrome();
    const QPointer<QWidget> Top(window());
    // 기다리는 동안 이 패널을 닫아도 다른 탭을 정리하고 알린다.
    Wfx::Later(window(), [At, Name] {
        return At->Query({{"action", "disconnect"}, {"path", '\\' + Name}}, Limit(60), hc::plugins::Turn::Wait);
    }, [Self = QPointer(this), At, Name, Key, Top](const Result<QJsonObject>& Reply) {
        Leaving().remove(Key);
        if (!Top) return;
        for (auto* Panel : CPanelSet::All(Top)) {
            if (Reply.HasValue()) Panel->leavePlugin(*At, Name);
            Panel->syncPanelChrome();
        }
        if (Reply.HasValue()) { if (Self) Self->pluginMessage(tr("%1의 연결을 끊었습니다.").arg(Wfx::PlainText(Name))); }
        else Warn(Top, tr("연결 끊기"), tr("%1의 연결을 끊지 못했습니다.").arg(Wfx::PlainText(Name)) + '\n' + Wfx::Explain(Reply.Failure()));
    });
}

// 끊은 연결 안에 있던 탭을 플러그인 최상위로 옮긴다. 그대로 두면 새로 고칠 때 다시 연결한다.
void CmpPanel::leavePlugin(const hc::wfx::Mount& At, const QString& Name)
{
    for (const auto& Tab : std::as_const(vecTabStates)) {
        auto* Model = static_cast<CFSModel*>(Tab->Model);
        if (!Model) continue;
        const auto Where = Model->WorkspaceLocation();
        if (!Wfx::IsWfx(Where)) continue;
        const auto Root = QString::fromStdString(Where.root_);
        if (Root.section(':', 1, 1) != At.Key() || Wfx::Connection(Wfx::RemotePath(Root)).compare(Name, Qt::CaseInsensitive)) continue;
        if (Model->IsLoading()) Model->CancelNavigation(true);
        Model->ChangeDirectory("\\");
    }
}

void CmpPanel::showPluginEvents()
{
    QString Path;
    const auto At = pluginMount(&Path);
    if (!At) return;
    auto* Dialog = new QDialog(window());
    Dialog->setObjectName("hc.wfx.events");
    Dialog->setAttribute(Qt::WA_DeleteOnClose);
    Dialog->setWindowTitle(tr("연결 기록"));
    auto* Rows = new QVBoxLayout(Dialog);
    auto* Note = new QLabel(tr("기록을 읽는 중…"), Dialog);
    Note->setObjectName("hc.wfx.events.note");
    Note->setTextFormat(Qt::PlainText);
    Note->setWordWrap(true);
    Rows->addWidget(Note);
    auto* List = new QTreeWidget(Dialog);
    List->setObjectName("hc.wfx.events.list");
    List->setRootIsDecorated(false);
    List->setHeaderLabels({tr("시각"), tr("내용")});
    List->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    List->hide();
    Rows->addWidget(List, 1);
    Rows->addStretch();
    auto* Footer = hc::ui::ApplyDialogFrame(Dialog, {tr("연결 기록"), tr("%1 플러그인").arg(At->Name()), fm::ui::glyph::Server, true, true, false});
    auto* Close = new QPushButton(tr("닫기"), Dialog);
    hc::ui::MoveToFooter(Footer, Close, true);
    Close->setDefault(true);
    connect(Close, &QPushButton::clicked, Dialog, &QDialog::close);
    Dialog->resize(560, 420);
    Dialog->open();
    Wfx::Later(Dialog, [At] { return At->Events(Limit(10)); }, [Note, List](const Result<QVector<Wfx::Event>>& Reply) {
        if (!Reply.HasValue()) { Note->setText(tr("기록을 읽지 못했습니다.") + '\n' + Wfx::Explain(Reply.Failure())); return; }
        if (Reply.Value().isEmpty()) { Note->setText(tr("플러그인이 알린 기록이 없습니다.")); return; }
        // 최근 것이 위로 온다.
        for (auto It = Reply.Value().crbegin(); It != Reply.Value().crend(); ++It)
            new QTreeWidgetItem(List, {QDateTime::fromMSecsSinceEpoch(It->utcMs_).toString("yyyy-MM-dd HH:mm:ss"), EventName(It->type_)});
        Note->hide();
        List->show();
    });
}

bool CmpPanel::RunInPlugin(const QString& Command)
{
    const auto Tab = retrieveFocusState();
    auto* Model = Tab && !Tab->tool_ ? static_cast<CFSModel*>(Tab->Model) : nullptr;
    if (!Model || !Wfx::IsWfx(Model->WorkspaceLocation())) return false;
    const auto Place = QString::fromStdString(Model->WorkspaceLocation().root_);
    if (Command.compare("cd", Qt::CaseInsensitive) == 0) { pluginMessage(Wfx::DisplayPath(Place)); return true; }
    if (Command.startsWith("cd ", Qt::CaseInsensitive)) return false;
    const auto At = Wfx::Mounts::Shared().Find(Place);
    if (!At || !At->TakesCommands()) {
        // 이 PC의 셸로 넘기면 서버에서 실행한 줄 안다.
        pluginMessage(tr("이 플러그인은 명령을 받지 않습니다."));
        return true;
    }
    // 명령에는 비밀번호가 들어갈 수 있다. 알림에는 첫 낱말만 보인다.
    const auto Verb = Wfx::PlainText(Command.section(' ', 0, 0), 32);
    const QPointer<CFSModel> Guard(Model);
    pluginMessage(tr("%1 플러그인에 전달했습니다 · %2").arg(At->Name(), Verb));
    Wfx::Later(this, [At, Place, Command] { return At->Execute(Wfx::RemotePath(Place), "quote " + Command, Limit(120)); },
        [this, Guard, At, Verb](const Result<Wfx::Opened>& Reply) {
            const bool Unsupported = Reply.HasValue() ? Reply.Value().code_ == -1 : Reply.Failure().category_ == hc::storage::ErrorCategory::Unsupported;
            if (Unsupported) {
                At->RefuseCommands();
                pluginMessage(tr("이 플러그인은 명령을 받지 않습니다."));
                emit sigTerminalChanged();
                return;
            }
            if (!Reply.HasValue()) {
                pluginMessage(tr("%1 플러그인이 명령을 처리하지 못했습니다 · %2 · %3").arg(At->Name(), Verb, Wfx::Explain(Reply.Failure())));
                return;
            }
            pluginMessage(tr("%1 플러그인이 명령을 처리했습니다 · %2").arg(At->Name(), Verb));
            if (Reply.Value().code_ == -2) {
                const auto Next = Wfx::Target(*At, Reply.Value().target_);
                const auto Current = retrieveFocusState();
                // 같은 플러그인 안의 이동은 방금 입력한 명령의 결과다. 밖으로 나갈 때만 묻는다.
                if (!Wfx::DisplayPath(Next).isEmpty()) { if (Guard && Current && Current->Model == Guard) ChangeCurrentPath(Next, {}); }
                else followPluginTarget(Guard, At, Reply.Value().target_, Verb);
                return;
            }
            emit Wfx::Mounts::Shared().Modified(At->Key());
        });
    return true;
}

void CmpPanel::DescribePluginCommandLine(fm::ui::CommandLine* Line) const
{
    QString Path;
    const auto At = Terminal() ? nullptr : pluginMount(&Path);
    const bool Taken = !At || At->TakesCommands();
    Line->lineEdit()->setEnabled(Taken);
    if (!At) return;
    const auto Full = At->Name() + ':' + Path;
    Line->setPrompt(Full);
    if (auto* Prompt = Line->findChild<QLabel*>()) {
        constexpr int MaximumWidth = 240;
        auto Text = hc::ui::CommandLinePrompt(Full, 36);
        for (int Count = 35; Count >= 8 && Prompt->fontMetrics().horizontalAdvance(Text) > MaximumWidth; --Count) Text = hc::ui::CommandLinePrompt(Full, Count);
        Prompt->setTextFormat(Qt::PlainText);
        Prompt->setMaximumWidth(MaximumWidth);
        Prompt->setText(Text);
        Prompt->setAccessibleName(Full);
    }
    Line->lineEdit()->setPlaceholderText(Taken ? tr("명령 입력 — Return: %1 플러그인에 전달").arg(At->Name()) : tr("%1 플러그인은 명령을 받지 않습니다").arg(At->Name()));
    Line->setToolTip(Taken ? tr("명령을 이 PC에서 실행하지 않고 플러그인에 보냅니다.") : tr("이 플러그인에는 명령을 받는 기능이 없습니다."));
}

bool CmpPanel::ShowPluginProperties(CFSModel* Model, const QModelIndex& Index)
{
    const auto Entry = Model ? Model->GetFileInfo(Index) : nsHC::TySpFileSource{};
    if (!Entry || !Entry->storageEntry_ || !Wfx::IsWfx(Entry->storageEntry_->locator_)) return false;
    const auto Place = QString::fromStdString(Entry->storageEntry_->locator_.root_);
    const auto At = Wfx::Mounts::Shared().Find(Place);
    // 플러그인에 속성 창이 없으면 HC의 권한 창이 대신한다.
    const auto Here = [Row = QPersistentModelIndex(Index)] {
        if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge(); Bridge && Row.isValid()) Bridge->PromptFileAttributes(Row);
    };
    if (!At || !At->Has("FsExecuteFile")) { Here(); return true; }
    pluginMessage(tr("%1 플러그인의 속성 창을 여는 중 · %2").arg(At->Name(), Wfx::PlainText(Entry->Name_)));
    Wfx::Later(this, [At, Place] { return At->Execute(Wfx::RemotePath(Place), "properties", Limit(600)); }, [this, At, Here](const Result<Wfx::Opened>& Reply) {
        pluginMessage({});
        if (Reply.HasValue() ? Reply.Value().code_ == -1
            : Reply.Failure().category_ == hc::storage::ErrorCategory::Unsupported || Reply.Failure().code_ == "host-wfx-ui-denied") Here();
        else if (!Reply.HasValue())
            Warn(window(), tr("%1 플러그인").arg(At->Name()), tr("속성 창을 열지 못했습니다.") + '\n' + Wfx::Explain(Reply.Failure()));
    });
    return true;
}
