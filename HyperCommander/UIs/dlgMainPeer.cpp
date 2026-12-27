#include "stdafx.h"
#include "dlgMain.hpp"

/// UIs
#include "cmpPanel.hpp"
#include "soloMode.hpp"

/// 고유 라이브러리
#include "UniqueLibs/remote/linkFailure.hpp"
#include "UniqueLibs/remote/panelSessions.hpp"

/// 외부 라이브러리
#include <fmwidgets/CommandLine.h>

// 다른 PC와 연결이 끊긴 동안의 명령 줄(시안 PeerUpdating). 평소의 안내는 dlgMainTerminal.cpp 가 맡는다.

namespace {
namespace RemotePanel = hc::remote::panel;
using RemotePanel::State;

// 지금 명령을 보낼 수 없는 PC에 있으면 그 이유를 돌려준다.
QString Blocked(const QString& Path)
{
    const auto At = RemotePanel::IsPeer(Path) ? RemotePanel::ParsePath(Path) : std::nullopt;
    if (!At) return {};
    const auto Id = RemotePanel::Id(*At);
    const auto Now = RemotePanel::Sessions::Shared().Status(Id);
    if (Now != State::Updating && Now != State::Retrying && Now != State::Waiting && Now != State::Failed) return {};
    return QMainUI::tr("%1에 다시 연결되면 명령을 실행할 수 있습니다").arg(RemotePanel::PcLabel(Id));
}
}

void QMainUI::initializePeerCommandLine()
{
    for (auto* Panel : {ui.cmpLeftPanel, ui.cmpRightPanel}) {
        connect(Panel, &CmpPanel::sigTerminalChanged, this, &QMainUI::syncPeerCommandLine);
        connect(Panel, &CmpPanel::sigTerminalChanged, this, &QMainUI::syncWindowTitle);
        connect(Panel, &CmpPanel::sigTitleChanged, this, &QMainUI::syncWindowTitle);
    }
    RemotePanel::Sessions::Shared().Observe(this, [this](const QString& Key) {
        const auto* Panel = retrieveSrcPanel();
        if (!Panel || !RemotePanel::IsPeer(Panel->CurrentPath()) || Panel->CurrentPath().section('/', 2, 2) != Key) return;
        syncCommandLine();
        syncPeerCommandLine();
    });
}

void QMainUI::syncPeerCommandLine()
{
    const auto* Panel = retrieveSrcPanel();
    if (!Panel || !commandLine_ || Panel->Terminal()) return;
    if (const auto Reason = Blocked(Panel->CurrentPath()); !Reason.isEmpty()) commandLine_->lineEdit()->setPlaceholderText(Reason);
}

void QMainUI::syncWindowTitle()
{
    const auto* Panel = retrieveSrcPanel();
    // 미리 보기가 창을 모두 쓰면 보는 파일이 제목이다.
    const auto Preview = solo_ ? solo_->PreviewTitle() : QString();
    const auto Place = !Preview.isEmpty() ? Preview : Panel ? Panel->TitleText() : QString();
    const auto Name = QCoreApplication::applicationName();
    setWindowTitle(Place.isEmpty() ? Name : Place + " — " + Name);
}

// 적은 명령은 지우지 않는다. 다시 연결되면 그대로 실행할 수 있다.
bool QMainUI::holdPeerCommand(const QString& Command)
{
    const auto* Panel = retrieveSrcPanel();
    const auto Reason = Panel ? Blocked(Panel->CurrentPath()) : QString();
    if (Reason.isEmpty()) return false;
    statusBar()->showMessage(Reason, 8000);
    commandLine_->lineEdit()->setText(Command);
    return true;
}
