#include "stdafx.h"
#include "dlgMain.hpp"
#include "panelSet.hpp"

/// UIs
#include "Components/terminalPage.hpp"
#include "cmpPanel.hpp"
#include "cmpPanelGit.hpp"

/// 고유 라이브러리
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/commandUiConfig.hpp"
#include "UniqueLibs/remote/linkFailure.hpp"

/// 외부 라이브러리
#include <fmwidgets/CommandLine.h>

// 터미널 탭과 파일 패널 사이의 이동, 원격 위치의 명령 줄(시안 Terminal · Remote · PeerShell).

namespace {
namespace RemotePanel = hc::remote::panel;

QJsonObject ConnectionProfiles()
{
    return hc::settings::AppSettings().CommittedObject()["connections"].toObject();
}

bool Alive(const CTerminalPage* Page)
{
    return Page && (Page->CurrentState() == CTerminalPage::State::Open || Page->CurrentState() == CTerminalPage::State::Opening);
}
}

void QMainUI::bindTerminal(CmpPanel* Panel)
{
    connect(Panel, &CmpPanel::sigTerminalRequested, this, [this, Panel](const QString& Path) { openTerminal(Panel, Path); });
    connect(Panel, &CmpPanel::sigTerminalFolderRequested, this, [this, Panel](const QString& Path) {
        auto* Files = panels_->Target(Panel);
        if (!Files) Files = Panel;
        Files->UseFileTab();
        setActivePanel(Files);
        Files->ChangeCurrentPath(Path, {});
        Files->SetFocusView(Files->CurrentTabIndex());
    });
    connect(Panel, &CmpPanel::sigTerminalToggle, this, &QMainUI::ToggleTerminal);
    connect(Panel, &CmpPanel::sigTerminalChanged, this, [this, Panel] {
        if (Panel == retrieveSrcPanel()) syncCommandLine();
    });
}

QList<CmpPanel*> QMainUI::terminalPlaces(CmpPanel* Panel) const
{
    QList<CmpPanel*> Result;
    if (auto* Other = panels_->Target(Panel)) Result.append(Other);
    Result.append(Panel);
    for (auto* Each : panels_->Panels()) if (!Result.contains(Each)) Result.append(Each);
    return Result;
}

CTerminalPage* QMainUI::openTerminal(CmpPanel* From, const QString& Path)
{
    const auto At = RemotePanel::ParsePath(Path);
    if (!From || !At) return nullptr;
    // 파일 목록을 가리지 않도록 대상 패널에 연다. 두 화면을 나란히 보며 일한다. 패널이 하나면 같은 패널의 새 탭이다.
    auto* Panel = panels_->Target(From);
    if (!Panel) Panel = From;
    auto* Page = Panel->OpenTerminal(*At);
    if (Page) showTerminal(Panel, Page);
    return Page;
}

void QMainUI::showTerminal(CmpPanel* Panel, CTerminalPage* Page)
{
    Panel->ShowTab(Panel->ToolTab(Page));
    setActivePanel(Panel);
    KeepInputFocus();
    Page->EnsureKeyboardFocusOnView();
    syncCommandLine();
}

void QMainUI::ToggleTerminal()
{
    auto* Panel = retrieveSrcPanel();
    auto* Other = retrieveDstPanel();
    if (!Panel) return;
    if (Panel->Terminal()) {
        // 파일 목록이 보이는 대상 패널로 간다. 거기도 도구 화면이면 이 패널의 파일 탭을 앞에 둔다.
        auto* Files = !Other || Other->IsToolTab() ? Panel : Other;
        Files->UseFileTab();
        setActivePanel(Files);
        Files->SetFocusView(Files->CurrentTabIndex());
        syncCommandLine();
        return;
    }
    const auto Path = Panel->CurrentPath();
    const auto At = RemotePanel::IsRemote(Path) ? RemotePanel::ParsePath(Path) : std::nullopt;
    for (auto* Where : terminalPlaces(Panel))
        if (auto* Page = Where->FindTerminal(At ? RemotePanel::Id(*At) : QString())) { showTerminal(Where, Page); return; }
    if (!At || !openTerminal(Panel, Path))
        statusBar()->showMessage(tr("SSH 서버나 다른 PC의 폴더에서 터미널을 열 수 있습니다."), 8000);
}

void QMainUI::OpenTerminalHere()
{
    auto* Panel = retrieveSrcPanel();
    if (!Panel) return;
    if (const auto* Page = Panel->Terminal()) {
        if (auto* Next = Panel->OpenTerminal(Page->Folder())) showTerminal(Panel, Next);
        return;
    }
    if (!hc::remote::panel::IsRemote(Panel->CurrentPath()) || !openTerminal(Panel, Panel->CurrentPath()))
        statusBar()->showMessage(tr("SSH 서버나 다른 PC의 폴더에서 터미널을 열 수 있습니다."), 8000);
}

// 원격 위치의 명령은 그 서버의 터미널 탭에서 실행한다. 이 PC의 셸로 넘기지 않는다.
bool QMainUI::runInTerminal(const QString& Command)
{
    auto* Panel = retrieveSrcPanel();
    if (!Panel) return false;
    if (auto* Page = Panel->Terminal()) {
        if (!Page->Run(Command)) statusBar()->showMessage(tr("셸이 끝났습니다. ‘새 셸 시작’을 누른 뒤 다시 실행하세요."), 8000);
        else Page->EnsureKeyboardFocusOnView();
        return true;
    }
    const auto Path = Panel->CommandLinePath();
    if (!RemotePanel::IsRemote(Path)) return false;
    const auto At = RemotePanel::ParsePath(Path);
    if (!At) return true;
    // 다른 폴더에 있는 셸에서 실행하면 엉뚱한 파일을 바꿀 수 있다. 같은 폴더의 셸만 다시 쓴다.
    for (auto* Where : terminalPlaces(Panel))
        if (auto* Page = Where->FindTerminal(RemotePanel::Id(*At)); Alive(Page) && Page->StaysIn(*At)) {
            Page->Run(Command);
            showTerminal(Where, Page);
            return true;
        }
    if (auto* Page = openTerminal(Panel, Path)) {
        if (Page->RequireFolder()) Page->Run(Command);
        else statusBar()->showMessage(tr("이 폴더로 이동할 수 없어 명령을 실행하지 않았습니다."), 8000);
    } else statusBar()->showMessage(tr("이 위치에서 터미널을 열지 못했습니다."), 8000);
    return true;
}

// 명령 줄의 안내, 아래쪽 단축키 줄, 상태 문구를 지금 입력을 받는 화면에 맞춘다.
void QMainUI::syncCommandLine()
{
    auto* Panel = retrieveSrcPanel();
    if (!Panel || !commandLine_) return;
    const auto* Page = Panel->Terminal();
    // 터미널 탭에서는 그 셸의 폴더를 보인다. 탭 뒤의 파일 목록은 다른 곳에 있을 수 있다.
    const auto Path = Page ? RemotePanel::Path(Page->Folder()) : Panel->CommandLinePath();
    updateCommandLinePrompt(Path);
    if (Page || RemotePanel::IsRemote(Path)) {
        const auto To = RemotePanel::Describe(Page ? Page->Key() : Path.section('/', 2, 2), ConnectionProfiles());
        const auto Run = Page ? tr("이 터미널에서 실행") : To.peer_ ? tr("%1의 터미널 탭에서 실행").arg(To.name_) : tr("이 서버의 터미널 탭에서 실행");
        commandLine_->lineEdit()->setPlaceholderText(tr("명령 입력 — Return: %1").arg(Run));
        commandLine_->setToolTip(To.peer_ ? tr("명령을 %1에서 실행합니다.").arg(To.name_) : tr("명령을 SSH 서버에서 실행합니다."));
    } else if (Path.startsWith("git://")) {
        const auto Description = Panel->Git()->TwoCommits() ? tr("명령은 저장소 폴더에서 실행합니다") :
            tr("명령은 현재 작업 폴더에서 실행합니다");
        commandLine_->lineEdit()->setPlaceholderText(Description);
        commandLine_->setToolTip(Description);
    } else refreshCommandHelp();
    Panel->DescribePluginCommandLine(commandLine_);
    const auto Note = !Page && Panel->Git() ? Panel->Git()->Note() : Page ? tr("터미널에 입력 중 · 위 일곱 개를 뺀 키는 모두 %1로 보냅니다").arg(Page->Peer() ? Page->Name() : tr("서버")) : QString();
    if (!Note.isEmpty()) statusBar()->showMessage(Note);
    else if (statusBar()->currentMessage() == terminalNote_) statusBar()->clearMessage();
    terminalNote_ = Note;
    if (const auto Bridge = TyStCommandMgr::GetInstance()->Bridge()) Bridge->SyncTerminalKeys();
}
